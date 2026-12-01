/* Reads the browser icons from the firmware's htmlviewer.res (flash0).
 *
 * File layout: u32 count, u32 0, then count * { u32 length, u32 offset }.
 * One of the entries is a zlib-compressed texture archive (u32 0x0131a5be,
 * u32 uncompressed size, zlib stream) that holds a GIM file; the icons are
 * 8-bit indexed, swizzled, RGBA8888 palette images in it. */

#include "cfg.h"

#ifdef PSP

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "psp_nf_icons.h"

#define NF_RES_PATH "flash0:/vsh/resource/htmlviewer.res"

/* image number inside the GIM and expected size, per icon slot */
static const struct { short idx, w, h; } nf_tab[NI_N] = {
	[NI_FILE] = {62, 32, 32}, [NI_FILE_F] = {63, 32, 32},
	[NI_BACK] = {71, 32, 32}, [NI_BACK_D] = {72, 32, 32}, [NI_BACK_F] = {73, 32, 32}, [NI_BACK_FD] = {74, 32, 32},
	[NI_FWD] = {64, 32, 32}, [NI_FWD_D] = {65, 32, 32}, [NI_FWD_F] = {66, 32, 32}, [NI_FWD_FD] = {67, 32, 32},
	[NI_RELOAD] = {77, 32, 32}, [NI_RELOAD_F] = {78, 32, 32},
	[NI_STOP] = {83, 32, 32}, [NI_STOP_F] = {84, 32, 32},
	[NI_HOME] = {60, 32, 32}, [NI_HOME_F] = {61, 32, 32},
	[NI_FAV] = {49, 32, 32}, [NI_FAV_D] = {50, 32, 32}, [NI_FAV_F] = {51, 32, 32}, [NI_FAV_FD] = {52, 32, 32},
	[NI_HIST] = {56, 32, 32}, [NI_HIST_D] = {57, 32, 32}, [NI_HIST_F] = {58, 32, 32}, [NI_HIST_FD] = {59, 32, 32},
	[NI_SEARCH] = {90, 32, 32}, [NI_SEARCH_D] = {91, 32, 32}, [NI_SEARCH_F] = {92, 32, 32}, [NI_SEARCH_FD] = {93, 32, 32},
	[NI_VIEW] = {79, 32, 32}, [NI_VIEW_F] = {80, 32, 32},
	[NI_TOOLS] = {81, 32, 32}, [NI_TOOLS_F] = {82, 32, 32},
	[NI_HELP] = {54, 32, 32}, [NI_HELP_D] = {55, 32, 32},
	[NI_B_CROSS] = {8, 17, 17}, [NI_B_CIRCLE] = {9, 17, 17}, [NI_B_SQUARE] = {36, 13, 13}, [NI_B_TRIANGLE] = {44, 16, 16},
};

static struct nf_pix nf_img[NI_N];
static int nf_loaded = 0, nf_count = 0;

static unsigned rd16(const unsigned char *p) { return p[0] | (p[1] << 8); }
static unsigned rd32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24); }

/* decode the 8-bit palette image inside GIM image block g[p .. p+sz) */
static void nf_decode(const unsigned char *g, unsigned p, unsigned sz, int slot)
{
	const unsigned char *img = NULL, *pal = NULL;
	unsigned isz = 0, psz = 0, q = p + 16;
	unsigned w, h, rb, hh, y, bx, by, r;
	unsigned char *pix, *out;
	const unsigned char *src;

	while (q + 16 <= p + sz) {
		unsigned t = rd16(g + q), s2 = rd32(g + q + 4);
		if (s2 < 16 || q + s2 > p + sz) return;
		if (t == 4) img = g + q + 16, isz = s2 - 16;
		else if (t == 5) pal = g + q + 16, psz = s2 - 16;
		q += s2;
	}
	if (!img || !pal || isz < 0x40 || psz < 0x40 + 1024) return;
	if (rd16(img + 4) != 5 || rd16(pal + 4) != 3) return;	/* index8 + RGBA8888 */
	w = rd16(img + 8); h = rd16(img + 10);
	if ((int)w != nf_tab[slot].w || (int)h != nf_tab[slot].h) return;
	rb = (w + 15) & ~15u; hh = (h + 7) & ~7u;
	if (isz - 0x40 < rb * hh) return;
	src = img + 0x40;
	/* one block: w*h packed indices followed by the 256 entry RGBA palette,
	 * so no per pixel colour expansion is done here or in the draw path */
	pix = (unsigned char *)malloc(rb * hh);
	out = (unsigned char *)malloc(w * h + 1024);
	if (!pix || !out) { free(pix); free(out); return; }
	if (rd16(img + 6) == 1) {	/* swizzled: 16 byte x 8 row blocks */
		unsigned i = 0;
		for (by = 0; by < hh; by += 8)
			for (bx = 0; bx < rb / 16; bx++)
				for (r = 0; r < 8; r++, i += 16)
					memcpy(pix + (by + r) * rb + bx * 16, src + i, 16);
	} else memcpy(pix, src, rb * hh);
	for (y = 0; y < h; y++)
		memcpy(out + y * w, pix + y * rb, w);
	memcpy(out + w * h, pal + 0x40, 1024);
	free(pix);
	nf_img[slot].w = (int)w; nf_img[slot].h = (int)h;
	nf_img[slot].idx = out; nf_img[slot].pal = out + w * h;
	nf_count++;
}

static void nf_scan_gim(const unsigned char *g, unsigned n)
{
	unsigned p = 0x20, end, idx = 0;
	int s;
	if (n < 0x40 || memcmp(g, "MIG.00.1PSP", 11) != 0 || rd16(g + 0x10) != 2) return;
	end = 0x10 + rd32(g + 0x14);
	if (end > n) end = n;
	while (p + 16 <= end) {
		unsigned t = rd16(g + p), sz = rd32(g + p + 4);
		if (sz < 16 || p + sz > n) break;
		if (t == 3) {
			for (s = 0; s < NI_N; s++)
				if (nf_tab[s].idx == (short)idx && !nf_img[s].idx) nf_decode(g, p, sz, s);
			idx++;
		}
		p += sz;
	}
}

int psp_nf_icons_load(void)
{
	FILE *f;
	unsigned char hdr[8], ent[8], *comp, *raw;
	unsigned n, i;
	if (nf_loaded) return nf_count;
	nf_loaded = 1;
	f = fopen(NF_RES_PATH, "rb");
	if (!f) return 0;
	if (fread(hdr, 1, 8, f) != 8) { fclose(f); return 0; }
	n = rd32(hdr);
	if (n == 0 || n > 64) { fclose(f); return 0; }
	for (i = 0; i < n && !nf_count; i++) {
		unsigned len, off, usz;
		uLongf outlen;
		unsigned char magic[8];
		if (fseek(f, 8 + 8 * i, SEEK_SET) != 0 || fread(ent, 1, 8, f) != 8) break;
		len = rd32(ent); off = rd32(ent + 4);
		if (len < 16 || len > 0x200000) continue;
		if (fseek(f, off, SEEK_SET) != 0 || fread(magic, 1, 8, f) != 8) continue;
		if (rd32(magic) != 0x0131a5beu) continue;
		usz = rd32(magic + 4);
		if (usz < 0x10000 || usz > 0x200000) continue;
		comp = (unsigned char *)malloc(len - 8);
		raw = (unsigned char *)malloc(usz);
		if (comp && raw && fread(comp, 1, len - 8, f) == len - 8) {
			outlen = usz;
			if (uncompress(raw, &outlen, comp, len - 8) == Z_OK) nf_scan_gim(raw, (unsigned)outlen);
		}
		free(comp); free(raw);
	}
	fclose(f);
	return nf_count;
}

const struct nf_pix *psp_nf_icons_get(int slot)
{
	if (slot < 0 || slot >= NI_N || !nf_img[slot].idx) return NULL;
	return &nf_img[slot];
}

void psp_nf_icons_free(void)
{
	int s;
	for (s = 0; s < NI_N; s++) { free(nf_img[s].idx); nf_img[s].idx = NULL; nf_img[s].pal = NULL; }
	nf_count = 0; nf_loaded = 0;
}

#endif
