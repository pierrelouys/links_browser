/* Icons of the Sony Internet Browser, read at run time from the PSP's own
 * flash (flash0:/vsh/resource/htmlviewer.res).  Nothing is bundled: when the
 * file cannot be read the browser falls back to its built-in pixel icons. */
#ifndef PSP_NF_ICONS_H
#define PSP_NF_ICONS_H

enum {
	NI_FILE, NI_FILE_F,
	NI_BACK, NI_BACK_D, NI_BACK_F, NI_BACK_FD,
	NI_FWD, NI_FWD_D, NI_FWD_F, NI_FWD_FD,
	NI_RELOAD, NI_RELOAD_F,
	NI_STOP, NI_STOP_F,
	NI_HOME, NI_HOME_F,
	NI_FAV, NI_FAV_D, NI_FAV_F, NI_FAV_FD,
	NI_HIST, NI_HIST_D, NI_HIST_F, NI_HIST_FD,
	NI_SEARCH, NI_SEARCH_D, NI_SEARCH_F, NI_SEARCH_FD,
	NI_VIEW, NI_VIEW_F,
	NI_TOOLS, NI_TOOLS_F,
	NI_HELP, NI_HELP_D,
	NI_B_CROSS, NI_B_CIRCLE, NI_B_SQUARE, NI_B_TRIANGLE,
	NI_N
};

struct nf_pix {
	int w, h;
	unsigned char *idx;	/* w * h palette indices, rows packed */
	const unsigned char *pal;	/* 256 * 4 RGBA entries, straight alpha */
};

/* Loads the icons (once).  Returns the number of icons that were found. */
int psp_nf_icons_load(void);
const struct nf_pix *psp_nf_icons_get(int slot);
void psp_nf_icons_free(void);

#endif
