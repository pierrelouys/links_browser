/* Media Engine draw backend: the main thread queues blits and fills into a ring in shared
 * uncached memory, the ME does the pixel work into the virtual framebuffer.
 * The ring replaces the framebuffer lock for drawing; me_draw_fence() waits for it to drain and
 * must be called before anything reads (or writes directly to) the framebuffer.
 *
 * NH_USE_ME defined: real ME worker.  Otherwise the same commands run synchronously on the CPU. */
#ifndef PSP_ME_DRAW_H
#define PSP_ME_DRAW_H

#ifdef __cplusplus
extern "C" {
#endif

/* Allocate the virtual framebuffer in main RAM (uncached alias, 64-byte aligned, zeroed) so the ME can
 * write it; returns NULL when the ME is not used (caller then keeps its VRAM buffer). */
void *me_draw_alloc_fb(unsigned size);
/* Start the ME worker (idempotent). Exits the app if the ME does not come up. */
int me_draw_start(void);
/* Framebuffer geometry: base = uncached address of the virtual framebuffer. Drains the ring first. */
void me_draw_configure(void *base, int pitch_bytes, int pixel_bytes);
/* Queue a copy of `rows` rows of `row_bytes` from src (row stride src_skip) to byte offset dst_off. */
void me_draw_blit(unsigned dst_off, const void *src, unsigned row_bytes, unsigned rows, unsigned src_skip);
/* Queue a solid fill of `rows` rows of `row_bytes` at byte offset dst_off. */
void me_draw_fill(unsigned dst_off, unsigned row_bytes, unsigned rows, unsigned color);
/* Wait until every queued operation has been executed. */
void me_draw_fence(void);

#ifdef __cplusplus
}
#endif
#endif
